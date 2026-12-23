#include "runtime/scene/scene_file.h"

#include <rapidjson/document.h>
#include <rapidjson/error/en.h>
#include <rapidjson/prettywriter.h>
#include <rapidjson/stringbuffer.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <span>
#include <string>

#include "runtime/core/error/error.h"
#include "runtime/core/utils/utf8.h"
#include "runtime/platform/fileio/fileio.h"
#include "runtime/resource/script_source.h"
#include "runtime/scene/detail/scene_file_lights.h"
#include "runtime/scene/entity.h"
#include "runtime/scene/scene.h"

namespace Incubator::Scene
{
    namespace
    {
        using Value = rapidjson::Value;
        using Writer = rapidjson::PrettyWriter<rapidjson::StringBuffer>;
        [[noreturn]] void fail(std::string_view field, std::string_view reason)
        {
            throw Error::Exception(Error::Code::IO, fmt::format("{}: {}", field, reason));
        }
        const Value& member(const Value& parent, const char* key, const std::string& where)
        {
            if (!parent.IsObject())
                fail(where, "expected object");
            const auto it = parent.FindMember(key);
            if (it == parent.MemberEnd())
                fail(where + "." + key, "missing field");
            return it->value;
        }
        float number(const Value& v, const std::string& where)
        {
            if (!v.IsNumber())
                fail(where, "expected number");
            const double n = v.GetDouble();
            if (!std::isfinite(n) || std::abs(n) > std::numeric_limits<float>::max())
                fail(where, "number out of range");
            return static_cast<float>(n);
        }
        template <size_t N>
        std::array<float, N> array(const Value& v, const std::string& where)
        {
            if (!v.IsArray() || v.Size() != N)
                fail(where, "invalid array length or type");
            std::array<float, N> result{};
            for (size_t i = 0; i < N; ++i)
                result[i] = number(v[static_cast<rapidjson::SizeType>(i)], where + "[" + std::to_string(i) + "]");
            return result;
        }
        glm::vec2 vec2(const Value& v, const std::string& where)
        {
            const auto a = array<2>(v, where);
            return {a[0], a[1]};
        }
        glm::vec3 vec3(const Value& v, const std::string& where)
        {
            const auto a = array<3>(v, where);
            return {a[0], a[1], a[2]};
        }
        glm::quat quat(const Value& v, const std::string& where)
        {
            const auto a = array<4>(v, where);
            return {a[3], a[0], a[1], a[2]};
        }
        std::string str(const Value& v, const std::string& where)
        {
            if (!v.IsString())
                fail(where, "expected string");
            return {v.GetString(), v.GetStringLength()};
        }
        uint32_t uintField(const Value& v, const std::string& where)
        {
            if (!v.IsUint64() && (!v.IsInt64() || v.GetInt64() < 0))
                fail(where, "expected non-negative integer");
            const uint64_t val = v.GetUint64();
            if (val > std::numeric_limits<uint32_t>::max())
                fail(where, "integer out of range");
            return static_cast<uint32_t>(val);
        }
        bool boolean(const Value& v, const std::string& where)
        {
            if (!v.IsBool())
                fail(where, "expected boolean");
            return v.GetBool();
        }
        template <typename T>
        T choice(const Value& v, const std::string& where,
                 std::initializer_list<std::pair<std::string_view, T>> choices)
        {
            const auto s = str(v, where);
            for (const auto& [name, result] : choices)
                if (s == name)
                    return result;
            fail(where, "unknown enum value");
        }
        template <typename F>
        auto checked(const std::string& field, F&& f)
        {
            try
            {
                return f();
            }
            catch (const Error::Exception& e)
            {
                fail(field, e.message());
            }
        }
        Model::ModelReference model(const Value& v, const std::string& p)
        {
            using namespace Render;
            const auto path = str(member(v, "path", p), p + ".path");
            const auto& prep = member(v, "prepare", p);
            const auto q = p + ".prepare";
            const auto& sampler = member(prep, "sampler", q);
            const auto s = q + ".sampler";
            Model::PrepareOptions o;
            o.mipMode = choice<TextureMipMode>(
                member(prep, "mipMode", q), q + ".mipMode",
                {{"baseLevel", TextureMipMode::BaseLevel}, {"fullChain", TextureMipMode::FullChain}});
            o.sampler.minFilter =
                choice<TextureFilter>(member(sampler, "minFilter", s), s + ".minFilter",
                                      {{"nearest", TextureFilter::Nearest}, {"linear", TextureFilter::Linear}});
            o.sampler.magFilter =
                choice<TextureFilter>(member(sampler, "magFilter", s), s + ".magFilter",
                                      {{"nearest", TextureFilter::Nearest}, {"linear", TextureFilter::Linear}});
            o.sampler.mipFilter = choice<MipFilter>(
                member(sampler, "mipFilter", s), s + ".mipFilter",
                {{"baseLevel", MipFilter::BaseLevel}, {"nearest", MipFilter::Nearest}, {"linear", MipFilter::Linear}});
            o.shading = choice<ShadingMode>(
                member(prep, "shading", q), q + ".shading",
                {{"unlit", ShadingMode::Unlit}, {"lambert", ShadingMode::Lambert}, {"pbr", ShadingMode::Pbr}});
            return checked(p + ".path", [&] { return Model::ModelReference(path, o); });
        }
        void vec(Writer& w, glm::vec3 v)
        {
            w.StartArray();
            w.Double(v.x);
            w.Double(v.y);
            w.Double(v.z);
            w.EndArray();
        }
        void rotation(Writer& w, glm::quat q)
        {
            w.StartArray();
            w.Double(q.x);
            w.Double(q.y);
            w.Double(q.z);
            w.Double(q.w);
            w.EndArray();
        }
        void key(Writer& w, const char* name)
        {
            w.Key(name);
        }
        void text(Writer& w, std::string_view s)
        {
            w.String(s.data(), static_cast<rapidjson::SizeType>(s.size()));
        }
        void writePerspective(Writer& w, const Perspective& perspective)
        {
            key(w, "perspective");
            w.StartObject();
            key(w, "verticalFov");
            w.Double(perspective.verticalFov);
            key(w, "nearPlane");
            w.Double(perspective.nearPlane);
            key(w, "farPlane");
            w.Double(perspective.farPlane);
            w.EndObject();
        }

        Perspective readPerspective(const Value& camera, const std::string& path)
        {
            const auto& value = member(camera, "perspective", path);
            const auto p = path + ".perspective";
            const Perspective perspective{
                number(member(value, "verticalFov", p), p + ".verticalFov"),
                number(member(value, "nearPlane", p), p + ".nearPlane"),
                number(member(value, "farPlane", p), p + ".farPlane")};
            if (!perspective.valid())
                fail(p, "expected 0 < verticalFov < pi and 0 < nearPlane < farPlane");
            return perspective;
        }

        void writeEntityLight(Writer& w, const LightComponent& light)
        {
            w.StartObject();
            key(w, "type");
            text(w, light.type == Render::LocalLightType::Spot ? "spot" : "point");
            key(w, "enabled");
            w.Bool(light.enabled);
            key(w, "color");
            vec(w, light.color);
            key(w, "intensity");
            w.Double(light.intensity);
            key(w, "range");
            w.Double(light.range);
            key(w, "innerConeAngle");
            w.Double(light.innerConeAngle);
            key(w, "outerConeAngle");
            w.Double(light.outerConeAngle);
            key(w, "castShadow");
            w.Bool(light.castShadow);
            w.EndObject();
        }
        LightComponent readEntityLight(const Value& li, const std::string& lp)
        {
            if (!li.IsObject())
                fail(lp, "expected object");
            LightComponent light;
            light.type = choice<Render::LocalLightType>(
                member(li, "type", lp), lp + ".type",
                {{"point", Render::LocalLightType::Point}, {"spot", Render::LocalLightType::Spot}});
            light.enabled = boolean(member(li, "enabled", lp), lp + ".enabled");
            light.color = vec3(member(li, "color", lp), lp + ".color");
            light.intensity = number(member(li, "intensity", lp), lp + ".intensity");
            light.range = number(member(li, "range", lp), lp + ".range");
            light.innerConeAngle = number(member(li, "innerConeAngle", lp), lp + ".innerConeAngle");
            light.outerConeAngle = number(member(li, "outerConeAngle", lp), lp + ".outerConeAngle");
            if (const auto cast = li.FindMember("castShadow"); cast != li.MemberEnd())
                light.castShadow = boolean(cast->value, lp + ".castShadow");
            if (!light.valid())
                fail(lp, "invalid light component parameters");
            return light;
        }
        std::filesystem::path filePath(std::string_view path)
        {
            if (path.empty() || path.find('\0') != std::string_view::npos || !Utils::Utf8::isValid(path))
                throw Error::Exception(Error::Code::IO, "Invalid UTF-8 scene file path");
            return Utils::Utf8::toFsPath(path);
        }
    }  // namespace

    std::string encodeScene(const SceneDescription& d)
    {
        if (const char* shadowErr = Render::invalidShadowSettingsReason(d.shadows))
            throw Error::Exception(Error::Code::CONFIG, shadowErr);
        if (!d.lighting.localLights.empty())
            throw Error::Exception(Error::Code::CONFIG,
                                   "Cannot encode legacy lighting.localLights; use entity light components");
        if (!d.valid())
        {
            bool hasPrimary = false;
            for (size_t i = 0; i < d.entities.size(); ++i)
            {
                const auto& camera = d.entities[i].camera;
                if (!camera)
                    continue;
                if (!camera->perspective.valid())
                    throw Error::Exception(Error::Code::CONFIG,
                                           fmt::format("entities[{}].camera.perspective: invalid projection", i));
                if (camera->primary && hasPrimary)
                    throw Error::Exception(Error::Code::CONFIG,
                                           fmt::format("entities[{}].camera.primary: multiple primary cameras", i));
                hasPrimary |= camera->primary;
            }
            for (size_t i = 0; i < d.entities.size(); ++i)
            {
                const auto& script = d.entities[i].script;
                if (!script)
                    continue;
                try
                {
                    if (Resource::normalizeScriptPath(script->path) != script->path)
                        throw Error::Exception(Error::Code::CONFIG,
                                               fmt::format("entities[{}].script.path: noncanonical script path", i));
                }
                catch (const Error::Exception& e)
                {
                    throw Error::Exception(Error::Code::CONFIG,
                                           fmt::format("entities[{}].script.path: {}", i, e.message()));
                }
            }
            throw Error::Exception(Error::Code::CONFIG, "Cannot encode invalid scene settings or entities");
        }
        int minorVersion = 6;
        for (const auto& entity : d.entities)
        {
            if (entity.script)
                minorVersion = 8;
            else if (entity.camera && minorVersion < 7)
                minorVersion = 7;
            if (!entity.model)
                continue;
            try
            {
                if (Model::ModelReference(entity.model->path(), entity.model->options()) != *entity.model)
                    throw Error::Exception(Error::Code::CONFIG, "Invalid scene model reference");
            }
            catch (const Error::Exception& e)
            {
                throw Error::Exception(Error::Code::CONFIG,
                                       fmt::format("Invalid scene model reference: {}", e.message()));
            }
        }
        rapidjson::StringBuffer buffer;
        Writer w(buffer);
        w.StartObject();
        key(w, "version");
        w.Int(1);
        key(w, "minorVersion");
        w.Int(minorVersion);
        key(w, "entities");
        w.StartArray();
        for (const auto& e : d.entities)
        {
            w.StartObject();
            key(w, "name");
            text(w, e.name);
            key(w, "parent");
            if (!e.parent)
                w.Null();
            else
                w.Uint64(static_cast<uint64_t>(*e.parent));
            key(w, "model");
            if (!e.model)
                w.Null();
            else
            {
                const auto& o = e.model->options();
                w.StartObject();
                key(w, "path");
                text(w, e.model->path());
                key(w, "prepare");
                w.StartObject();
                key(w, "mipMode");
                text(w, o.mipMode == Render::TextureMipMode::BaseLevel ? "baseLevel" : "fullChain");
                key(w, "sampler");
                w.StartObject();
                key(w, "minFilter");
                text(w, o.sampler.minFilter == Render::TextureFilter::Nearest ? "nearest" : "linear");
                key(w, "magFilter");
                text(w, o.sampler.magFilter == Render::TextureFilter::Nearest ? "nearest" : "linear");
                key(w, "mipFilter");
                text(w, o.sampler.mipFilter == Render::MipFilter::BaseLevel ? "baseLevel"
                        : o.sampler.mipFilter == Render::MipFilter::Nearest ? "nearest"
                                                                            : "linear");
                w.EndObject();
                key(w, "shading");
                text(w, o.shading == Render::ShadingMode::Unlit ? "unlit"
                        : o.shading == Render::ShadingMode::Pbr ? "pbr"
                                                                : "lambert");
                w.EndObject();
                w.EndObject();
            }
            key(w, "transform");
            w.StartObject();
            key(w, "position");
            vec(w, e.transform.position());
            key(w, "rotation");
            rotation(w, e.transform.rotation());
            key(w, "scale");
            vec(w, e.transform.scale());
            w.EndObject();
            key(w, "visible");
            w.Bool(e.visible);
            if (!e.materialOverrides.empty())
            {
                key(w, "materialOverrides");
                w.StartArray();
                for (const auto& ov : e.materialOverrides)
                {
                    w.StartObject();
                    key(w, "materialSlot");
                    w.Uint(ov.materialSlot);
                    key(w, "color");
                    w.StartArray();
                    for (float c : ov.color)
                        w.Double(c);
                    w.EndArray();
                    key(w, "roughnessMode");
                    text(w, ov.roughnessMode == Render::MaterialParameterMode::FixedValue ? "fixed"
                                                                                          : "textureFactor");
                    key(w, "roughness");
                    w.Double(ov.roughness);
                    key(w, "metallicMode");
                    text(w, ov.metallicMode == Render::MaterialParameterMode::FixedValue ? "fixed"
                                                                                         : "textureFactor");
                    key(w, "metallic");
                    w.Double(ov.metallic);
                    if (ov.doubleSided.has_value())
                    {
                        key(w, "doubleSided");
                        w.Bool(*ov.doubleSided);
                    }
                    w.EndObject();
                }
                w.EndArray();
            }
            if (e.light.has_value())
            {
                key(w, "light");
                writeEntityLight(w, *e.light);
            }
            if (e.camera)
            {
                key(w, "camera");
                w.StartObject();
                key(w, "primary");
                w.Bool(e.camera->primary);
                writePerspective(w, e.camera->perspective);
                w.EndObject();
            }
            if (e.script)
            {
                key(w, "script");
                w.StartObject();
                key(w, "path");
                text(w, e.script->path);
                w.EndObject();
            }
            w.EndObject();
        }
        w.EndArray();
        key(w, "camera");
        w.StartObject();
        key(w, "position");
        vec(w, d.camera.position());
        key(w, "rotation");
        rotation(w, d.camera.rotation());
        writePerspective(w, d.camera.perspective());
        w.EndObject();
        key(w, "lighting");
        w.StartObject();
        key(w, "direction");
        vec(w, d.lighting.direction);
        key(w, "color");
        vec(w, d.lighting.color);
        key(w, "intensity");
        w.Double(d.lighting.intensity);
        key(w, "ambient");
        w.Double(d.lighting.ambient);
        w.EndObject();
        key(w, "display");
        w.StartObject();
        key(w, "toneMapping");
        text(w, d.display.toneMapping == Render::ToneMappingMode::Off        ? "off"
                : d.display.toneMapping == Render::ToneMappingMode::AcesFilmic ? "aces"
                                                                               : "reinhard");
        key(w, "exposureEv");
        w.Double(d.display.exposureEv);
        if (minorVersion >= 3)
        {
            key(w, "skyboxEnabled");
            w.Bool(d.display.skyboxEnabled);
            key(w, "bloomEnabled");
            w.Bool(d.display.bloomEnabled);
            key(w, "bloomThreshold");
            w.Double(d.display.bloomThreshold);
            key(w, "bloomIntensity");
            w.Double(d.display.bloomIntensity);
        }
        if (minorVersion >= 4)
        {
            key(w, "environmentPath");
            text(w, d.environmentPath);
            key(w, "ssaoEnabled");
            w.Bool(d.display.ssaoEnabled);
            key(w, "ssaoRadius");
            w.Double(d.display.ssaoRadius);
            key(w, "ssaoBias");
            w.Double(d.display.ssaoBias);
            key(w, "ssaoIntensity");
            w.Double(d.display.ssaoIntensity);
        }
        if (minorVersion >= 5)
        {
            key(w, "iblEnabled");
            w.Bool(d.iblEnabled);
            key(w, "fxaaEnabled");
            w.Bool(d.fxaaEnabled);
        }
        w.EndObject();
        if (minorVersion >= 5)
        {
            key(w, "shadows");
            w.StartObject();
            key(w, "enabled");
            w.Bool(d.shadows.enabled);
            key(w, "center");
            vec(w, d.shadows.center);
            key(w, "halfExtent");
            w.StartArray();
            w.Double(d.shadows.halfExtent.x);
            w.Double(d.shadows.halfExtent.y);
            w.EndArray();
            key(w, "nearPlane");
            w.Double(d.shadows.nearPlane);
            key(w, "farPlane");
            w.Double(d.shadows.farPlane);
            key(w, "depthBias");
            w.Double(d.shadows.depthBias);
            key(w, "resolution");
            w.Uint(d.shadows.resolution);
            key(w, "normalBias");
            w.Double(d.shadows.normalBias);
            key(w, "fitToBounds");
            w.Bool(d.shadows.fitToBounds);
            key(w, "cascadeCount");
            w.Uint(d.shadows.cascadeCount);
            key(w, "cascadeSplitLambda");
            w.Double(d.shadows.cascadeSplitLambda);
            key(w, "maxDistance");
            w.Double(d.shadows.maxDistance);
            key(w, "cascadeBlendRatio");
            w.Double(d.shadows.cascadeBlendRatio);
            key(w, "spotShadowResolution");
            w.Uint(d.shadows.spotShadowResolution);
            key(w, "spotShadowDepthBias");
            w.Double(d.shadows.spotShadowDepthBias);
            key(w, "spotShadowNormalBias");
            w.Double(d.shadows.spotShadowNormalBias);
            w.EndObject();
        }
        key(w, "clearColor");
        w.StartArray();
        for (float c : d.clearColor)
            w.Double(c);
        w.EndArray();
        w.EndObject();
        return {buffer.GetString(), buffer.GetSize()};
    }

    SceneDescription decodeScene(std::string_view json)
    {
        if (!Utils::Utf8::isValid(json) || json.find('\0') != std::string_view::npos)
            fail("JSON", "invalid UTF-8 or embedded NUL");
        if (json.starts_with("\xef\xbb\xbf"))
            fail("JSON", "BOM is not supported");
        rapidjson::Document doc;
        doc.Parse<rapidjson::kParseValidateEncodingFlag>(json.data(), json.size());
        if (doc.HasParseError())
            fail("JSON",
                 fmt::format("{} at byte {}", rapidjson::GetParseError_En(doc.GetParseError()), doc.GetErrorOffset()));
        const auto& version = member(doc, "version", "root");
        if (!version.IsInt() || version.GetInt() != 1)
            fail("version", "expected integer 1");
        int minorVersion = 0;
        if (const auto minorIt = doc.FindMember("minorVersion"); minorIt != doc.MemberEnd())
        {
            if (!minorIt->value.IsInt() || minorIt->value.GetInt() < 0 || minorIt->value.GetInt() > 8)
                fail("minorVersion", "expected integer in [0, 8]");
            minorVersion = minorIt->value.GetInt();
        }
        const auto& entities = member(doc, "entities", "root");
        if (!entities.IsArray())
            fail("entities", "expected array");
        SceneDescription result;
        bool hasPrimary = false;
        for (rapidjson::SizeType i = 0; i < entities.Size(); ++i)
        {
            const auto p = "entities[" + std::to_string(i) + "]";
            const auto& e = entities[i];
            const auto& m = member(e, "model", p);
            EntityDescription item;
            const auto name = e.FindMember("name");
            if (name != e.MemberEnd())
            {
                item.name = str(name->value, p + ".name");
                if (!validEntityName(item.name))
                    fail(p + ".name", "expected UTF-8 without NUL");
            }
            if (minorVersion >= 1)
            {
                const auto& parent = member(e, "parent", p);
                if (!parent.IsNull())
                {
                    if (!parent.IsInt64() && !parent.IsUint64())
                        fail(p + ".parent", "expected non-negative integer or null");
                    if (parent.IsInt64() && parent.GetInt64() < 0)
                        fail(p + ".parent", "parent index out of range");
                    const uint64_t idx = parent.GetUint64();
                    if (idx >= entities.Size() || idx > std::numeric_limits<size_t>::max())
                        fail(p + ".parent", "parent index out of range");
                    item.parent = static_cast<size_t>(idx);
                }
            }
            if (!m.IsNull())
                item.model = model(m, p + ".model");
            const auto& t = member(e, "transform", p);
            const auto tp = p + ".transform";
            const auto position = vec3(member(t, "position", tp), tp + ".position");
            const auto r = quat(member(t, "rotation", tp), tp + ".rotation");
            const auto scale = vec3(member(t, "scale", tp), tp + ".scale");
            item.transform = checked(tp, [&] { return Transform(position, r, scale); });
            const auto& visible = member(e, "visible", p);
            if (!visible.IsBool())
                fail(p + ".visible", "expected boolean");
            item.visible = visible.GetBool();
            if (minorVersion >= 2)
            {
                if (const auto ovIt = e.FindMember("materialOverrides"); ovIt != e.MemberEnd())
                {
                    const auto op = p + ".materialOverrides";
                    if (!ovIt->value.IsArray())
                        fail(op, "expected array");
                    if (!ovIt->value.Empty() && !item.model)
                        fail(op, "materialOverrides requires non-null model");
                    for (rapidjson::SizeType k = 0; k < ovIt->value.Size(); ++k)
                    {
                        const auto kp = op + "[" + std::to_string(k) + "]";
                        const auto& ovObj = ovIt->value[k];
                        const auto& slotVal = member(ovObj, "materialSlot", kp);
                        if (!slotVal.IsUint64() && (!slotVal.IsInt64() || slotVal.GetInt64() < 0))
                            fail(kp + ".materialSlot", "expected non-negative integer");
                        const uint64_t slot64 = slotVal.GetUint64();
                        if (slot64 > std::numeric_limits<uint32_t>::max())
                            fail(kp + ".materialSlot", "materialSlot out of range");
                        MaterialOverride ov;
                        ov.materialSlot = static_cast<uint32_t>(slot64);
                        ov.color = array<3>(member(ovObj, "color", kp), kp + ".color");
                        ov.roughnessMode = choice<Render::MaterialParameterMode>(
                            member(ovObj, "roughnessMode", kp), kp + ".roughnessMode",
                            {{"textureFactor", Render::MaterialParameterMode::TextureFactor},
                             {"fixed", Render::MaterialParameterMode::FixedValue}});
                        ov.roughness = number(member(ovObj, "roughness", kp), kp + ".roughness");
                        ov.metallicMode = choice<Render::MaterialParameterMode>(
                            member(ovObj, "metallicMode", kp), kp + ".metallicMode",
                            {{"textureFactor", Render::MaterialParameterMode::TextureFactor},
                             {"fixed", Render::MaterialParameterMode::FixedValue}});
                        ov.metallic = number(member(ovObj, "metallic", kp), kp + ".metallic");
                        if (const auto dsIt = ovObj.FindMember("doubleSided"); dsIt != ovObj.MemberEnd())
                        {
                            if (!dsIt->value.IsBool())
                                fail(kp + ".doubleSided", "expected boolean");
                            ov.doubleSided = dsIt->value.GetBool();
                        }
                        if (!ov.valid())
                            fail(kp, "material override values must be finite in [0, 1]");
                        const bool dup = std::ranges::any_of(item.materialOverrides, [&](const MaterialOverride& prev) {
                            return prev.materialSlot == ov.materialSlot;
                        });
                        if (dup)
                            fail(kp + ".materialSlot", "duplicate materialSlot override");
                        item.materialOverrides.push_back(ov);
                    }
                    std::ranges::sort(item.materialOverrides, {}, &MaterialOverride::materialSlot);
                }
            }
            if (minorVersion >= 6)
            {
                if (const auto lightIt = e.FindMember("light"); lightIt != e.MemberEnd())
                    item.light = readEntityLight(lightIt->value, p + ".light");
            }
            if (minorVersion >= 7)
            {
                if (const auto it = e.FindMember("camera"); it != e.MemberEnd())
                {
                    const auto path = p + ".camera";
                    const bool primary = boolean(member(it->value, "primary", path), path + ".primary");
                    if (primary && hasPrimary)
                        fail(path + ".primary", "multiple primary cameras");
                    item.camera = CameraComponent{readPerspective(it->value, path), primary};
                    hasPrimary |= primary;
                }
            }
            if (minorVersion >= 8)
            {
                if (const auto it = e.FindMember("script"); it != e.MemberEnd())
                {
                    const auto path = p + ".script";
                    if (!it->value.IsObject())
                        fail(path, "expected object");
                    const auto& scriptPathValue = member(it->value, "path", path);
                    if (!scriptPathValue.IsString())
                        fail(path + ".path", "expected non-empty string");
                    const std::string_view rawPath(scriptPathValue.GetString(), scriptPathValue.GetStringLength());
                    item.script = ScriptComponent{
                        checked(path + ".path", [&] { return Resource::normalizeScriptPath(rawPath); })};
                }
            }
            result.entities.push_back(std::move(item));
        }
        if (const auto hierarchyError = findInvalidParentHierarchy(result.entities))
            fail("entities[" + std::to_string(hierarchyError->entityIndex) + "].parent", hierarchyError->reason);
        const auto& c = member(doc, "camera", "root");
        const auto cp = vec3(member(c, "position", "camera"), "camera.position");
        const auto cr = quat(member(c, "rotation", "camera"), "camera.rotation");
        const auto p = readPerspective(c, "camera");
        result.camera = checked("camera", [&] { return Camera(cp, cr, p); });
        const auto& l = member(doc, "lighting", "root");
        result.lighting = {vec3(member(l, "direction", "lighting"), "lighting.direction"),
                           vec3(member(l, "color", "lighting"), "lighting.color"),
                           number(member(l, "intensity", "lighting"), "lighting.intensity"),
                           number(member(l, "ambient", "lighting"), "lighting.ambient")};
        if (minorVersion >= 6)
        {
            if (l.FindMember("localLights") != l.MemberEnd())
                fail("lighting.localLights", "localLights is not supported since scene version 1.6");
        }
        else if (minorVersion >= 3)
        {
            if (const auto lightsIt = l.FindMember("localLights"); lightsIt != l.MemberEnd())
            {
                if (!lightsIt->value.IsArray())
                    fail("lighting.localLights", "expected array");
                if (lightsIt->value.Size() > Render::MAX_LOCAL_LIGHTS)
                    fail("lighting.localLights", "local light count exceeds maximum");
                result.lighting.localLights.reserve(lightsIt->value.Size());
                for (rapidjson::SizeType k = 0; k < lightsIt->value.Size(); ++k)
                {
                    const auto lp = "lighting.localLights[" + std::to_string(k) + "]";
                    const auto& li = lightsIt->value[k];
                    Render::LocalLight light;
                    light.type = choice<Render::LocalLightType>(
                        member(li, "type", lp), lp + ".type",
                        {{"point", Render::LocalLightType::Point}, {"spot", Render::LocalLightType::Spot}});
                    light.enabled = boolean(member(li, "enabled", lp), lp + ".enabled");
                    light.position = vec3(member(li, "position", lp), lp + ".position");
                    light.direction = vec3(member(li, "direction", lp), lp + ".direction");
                    light.color = vec3(member(li, "color", lp), lp + ".color");
                    light.intensity = number(member(li, "intensity", lp), lp + ".intensity");
                    light.range = number(member(li, "range", lp), lp + ".range");
                    light.innerConeAngle = number(member(li, "innerConeAngle", lp), lp + ".innerConeAngle");
                    light.outerConeAngle = number(member(li, "outerConeAngle", lp), lp + ".outerConeAngle");
                    if (minorVersion >= 4)
                        if (const auto cast = li.FindMember("castShadow"); cast != li.MemberEnd())
                            light.castShadow = boolean(cast->value, lp + ".castShadow");
                    if (!light.valid())
                        fail(lp, "invalid local light parameters");
                    result.lighting.localLights.push_back(light);
                }
            }
        }
        if (!result.lighting.localLights.empty())
            Detail::convertLegacyLocalLightsToEntities(result);
        if (!result.lighting.valid())
            fail("lighting", "invalid value");
        const auto& disp = member(doc, "display", "root");
        if (minorVersion >= 3)
        {
            result.display.toneMapping =
                choice<Render::ToneMappingMode>(member(disp, "toneMapping", "display"), "display.toneMapping",
                                                {{"off", Render::ToneMappingMode::Off},
                                                 {"reinhard", Render::ToneMappingMode::Reinhard},
                                                 {"aces", Render::ToneMappingMode::AcesFilmic}});
            if (const auto skyIt = disp.FindMember("skyboxEnabled"); skyIt != disp.MemberEnd())
                result.display.skyboxEnabled = boolean(skyIt->value, "display.skyboxEnabled");
            if (const auto bloomIt = disp.FindMember("bloomEnabled"); bloomIt != disp.MemberEnd())
                result.display.bloomEnabled = boolean(bloomIt->value, "display.bloomEnabled");
            if (const auto thrIt = disp.FindMember("bloomThreshold"); thrIt != disp.MemberEnd())
                result.display.bloomThreshold = number(thrIt->value, "display.bloomThreshold");
            if (const auto intIt = disp.FindMember("bloomIntensity"); intIt != disp.MemberEnd())
                result.display.bloomIntensity = number(intIt->value, "display.bloomIntensity");
        }
        else
        {
            result.display.toneMapping =
                choice<Render::ToneMappingMode>(member(disp, "toneMapping", "display"), "display.toneMapping",
                                                {{"off", Render::ToneMappingMode::Off},
                                                 {"reinhard", Render::ToneMappingMode::Reinhard}});
        }
        if (minorVersion >= 4)
        {
            if (const auto path = disp.FindMember("environmentPath"); path != disp.MemberEnd())
                result.environmentPath = checked("display.environmentPath", [&] {
                    return normalizeEnvironmentPath(str(path->value, "display.environmentPath"));
                });
            if (const auto enabled = disp.FindMember("ssaoEnabled"); enabled != disp.MemberEnd())
                result.display.ssaoEnabled = boolean(enabled->value, "display.ssaoEnabled");
            if (const auto radius = disp.FindMember("ssaoRadius"); radius != disp.MemberEnd())
                result.display.ssaoRadius = number(radius->value, "display.ssaoRadius");
            if (const auto bias = disp.FindMember("ssaoBias"); bias != disp.MemberEnd())
                result.display.ssaoBias = number(bias->value, "display.ssaoBias");
            if (const auto intensity = disp.FindMember("ssaoIntensity"); intensity != disp.MemberEnd())
                result.display.ssaoIntensity = number(intensity->value, "display.ssaoIntensity");
        }
        if (minorVersion >= 5)
        {
            if (const auto ibl = disp.FindMember("iblEnabled"); ibl != disp.MemberEnd())
                result.iblEnabled = boolean(ibl->value, "display.iblEnabled");
            if (const auto fxaa = disp.FindMember("fxaaEnabled"); fxaa != disp.MemberEnd())
                result.fxaaEnabled = boolean(fxaa->value, "display.fxaaEnabled");
            if (const auto shadowsIt = doc.FindMember("shadows"); shadowsIt != doc.MemberEnd())
            {
                const auto& sh = shadowsIt->value;
                if (!sh.IsObject())
                    fail("shadows", "expected object");
                if (const auto it = sh.FindMember("enabled"); it != sh.MemberEnd())
                    result.shadows.enabled = boolean(it->value, "shadows.enabled");
                if (const auto it = sh.FindMember("center"); it != sh.MemberEnd())
                    result.shadows.center = vec3(it->value, "shadows.center");
                if (const auto it = sh.FindMember("halfExtent"); it != sh.MemberEnd())
                    result.shadows.halfExtent = vec2(it->value, "shadows.halfExtent");
                if (const auto it = sh.FindMember("nearPlane"); it != sh.MemberEnd())
                    result.shadows.nearPlane = number(it->value, "shadows.nearPlane");
                if (const auto it = sh.FindMember("farPlane"); it != sh.MemberEnd())
                    result.shadows.farPlane = number(it->value, "shadows.farPlane");
                if (const auto it = sh.FindMember("depthBias"); it != sh.MemberEnd())
                    result.shadows.depthBias = number(it->value, "shadows.depthBias");
                if (const auto it = sh.FindMember("resolution"); it != sh.MemberEnd())
                    result.shadows.resolution = uintField(it->value, "shadows.resolution");
                if (const auto it = sh.FindMember("normalBias"); it != sh.MemberEnd())
                    result.shadows.normalBias = number(it->value, "shadows.normalBias");
                if (const auto it = sh.FindMember("fitToBounds"); it != sh.MemberEnd())
                    result.shadows.fitToBounds = boolean(it->value, "shadows.fitToBounds");
                if (const auto it = sh.FindMember("cascadeCount"); it != sh.MemberEnd())
                    result.shadows.cascadeCount = uintField(it->value, "shadows.cascadeCount");
                if (const auto it = sh.FindMember("cascadeSplitLambda"); it != sh.MemberEnd())
                    result.shadows.cascadeSplitLambda = number(it->value, "shadows.cascadeSplitLambda");
                if (const auto it = sh.FindMember("maxDistance"); it != sh.MemberEnd())
                    result.shadows.maxDistance = number(it->value, "shadows.maxDistance");
                if (const auto it = sh.FindMember("cascadeBlendRatio"); it != sh.MemberEnd())
                    result.shadows.cascadeBlendRatio = number(it->value, "shadows.cascadeBlendRatio");
                if (const auto it = sh.FindMember("spotShadowResolution"); it != sh.MemberEnd())
                    result.shadows.spotShadowResolution = uintField(it->value, "shadows.spotShadowResolution");
                if (const auto it = sh.FindMember("spotShadowDepthBias"); it != sh.MemberEnd())
                    result.shadows.spotShadowDepthBias = number(it->value, "shadows.spotShadowDepthBias");
                if (const auto it = sh.FindMember("spotShadowNormalBias"); it != sh.MemberEnd())
                    result.shadows.spotShadowNormalBias = number(it->value, "shadows.spotShadowNormalBias");
                if (const char* err = Render::invalidShadowSettingsReason(result.shadows))
                    fail("shadows", err);
            }
        }
        result.display.exposureEv = number(member(disp, "exposureEv", "display"), "display.exposureEv");
        if (!std::isfinite(result.display.exposureEv) ||
            result.display.exposureEv < -Render::DisplaySettings::MAX_EXPOSURE_EV ||
            result.display.exposureEv > Render::DisplaySettings::MAX_EXPOSURE_EV)
            fail("display.exposureEv", "must be in [-8, 8]");
        if (!result.display.valid())
            fail("display", "invalid Bloom or SSAO settings");
        result.clearColor = array<4>(member(doc, "clearColor", "root"), "clearColor");
        if (!result.valid())
            fail("clearColor", "values must be in [0, 1]");
        return result;
    }

    SceneDescription readScene(FileIO::FileIO& io, std::string_view path)
    {
        const auto native = filePath(path);
        try
        {
            auto f = io.open(native, FileIO::OpenMode::Read);
            if (!f)
                fail("file", "cannot open");
            const auto size = f->size();
            if (size > std::string{}.max_size())
                fail("file", "too large");
            std::string data(static_cast<size_t>(size), '\0');
            size_t pos = 0;
            while (pos < data.size())
            {
                auto n = f->read(std::span(reinterpret_cast<uint8_t*>(data.data() + pos), data.size() - pos));
                if (!n)
                    fail("file", "short read");
                pos += n;
            }
            return decodeScene(data);
        }
        catch (const Error::Exception& e)
        {
            throw Error::Exception(Error::Code::IO, fmt::format("Scene file '{}': {}", path, e.message()));
        }
    }
    void writeScene(FileIO::FileIO& io, std::string_view path, const SceneDescription& d)
    {
        const auto data = encodeScene(d);
        const auto native = filePath(path);
        try
        {
            auto [temporary, file] = io.createTemporarySibling(native);
            try
            {
                size_t pos = 0;
                while (pos < data.size())
                {
                    auto n = file->write(
                        std::span(reinterpret_cast<const uint8_t*>(data.data() + pos), data.size() - pos));
                    if (!n)
                        fail("file", "short write");
                    pos += n;
                }
                file->flush();
                file->close();
                io.replaceFile(temporary, native);
            }
            catch (...)
            {
                file.reset();
                io.remove(temporary);
                throw;
            }
        }
        catch (const Error::Exception& e)
        {
            throw Error::Exception(Error::Code::IO, fmt::format("Scene file '{}': {}", path, e.message()));
        }
    }

    namespace Detail
    {
        glm::quat rotationFromNegativeZ(glm::vec3 direction)
        {
            const glm::dvec3 dir(direction);
            if (!std::isfinite(dir.x) || !std::isfinite(dir.y) || !std::isfinite(dir.z) ||
                glm::dot(dir, dir) == 0.0)
                fail("lighting.localLights.direction", "direction must be finite and nonzero");
            const glm::dvec3 from(0.0, 0.0, -1.0);
            const glm::dvec3 to = glm::normalize(dir);
            const double cosTheta = glm::dot(from, to);
            if (cosTheta > 1.0 - 1e-12)
                return glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
            if (cosTheta < -1.0 + 1e-12)
                return glm::quat(0.0f, 0.0f, 1.0f, 0.0f);
            const glm::dvec3 axis = glm::cross(from, to);
            return glm::quat(glm::normalize(glm::dquat(1.0 + cosTheta, axis.x, axis.y, axis.z)));
        }

        std::string encodeEntityLightJson(const LightComponent& light)
        {
            if (!light.valid())
                throw Error::Exception(Error::Code::CONFIG, "Invalid light component parameters");
            rapidjson::StringBuffer buffer;
            Writer w(buffer);
            writeEntityLight(w, light);
            return {buffer.GetString(), buffer.GetSize()};
        }

        LightComponent decodeEntityLightJson(std::string_view json, std::string_view fieldPath)
        {
            const std::string path(fieldPath);
            if (!Utils::Utf8::isValid(json) || json.find('\0') != std::string_view::npos)
                fail(path, "invalid UTF-8 or embedded NUL");
            rapidjson::Document doc;
            doc.Parse<rapidjson::kParseValidateEncodingFlag>(json.data(), json.size());
            if (doc.HasParseError())
                fail(path,
                     fmt::format("{} at byte {}", rapidjson::GetParseError_En(doc.GetParseError()), doc.GetErrorOffset()));
            return readEntityLight(doc, path);
        }

        void convertLegacyLocalLightsToEntities(SceneDescription& description)
        {
            // 先校验原有父级索引，避免越界索引误指新追加的灯光实体。
            if (const auto hierarchyError = findInvalidParentHierarchy(description.entities))
                fail("entities[" + std::to_string(hierarchyError->entityIndex) + "].parent", hierarchyError->reason);
            const size_t existingLights = static_cast<size_t>(
                std::ranges::count_if(description.entities, [](const auto& e) { return e.light.has_value(); }));
            const auto& legacyLights = description.lighting.localLights;
            if (existingLights > Render::MAX_LOCAL_LIGHTS ||
                legacyLights.size() > Render::MAX_LOCAL_LIGHTS - existingLights)
                fail("lighting.localLights", "local light count exceeds maximum");

            std::vector<EntityDescription> converted;
            converted.reserve(legacyLights.size());
            for (size_t k = 0; k < legacyLights.size(); ++k)
            {
                const auto& light = legacyLights[k];
                const std::string lp = "lighting.localLights[" + std::to_string(k) + "]";
                if (!light.valid())
                    fail(lp, "invalid local light parameters");
                EntityDescription item;
                item.name = (light.type == Render::LocalLightType::Spot ? "Spot Light " : "Point Light ") +
                            std::to_string(k + 1);
                item.parent = std::nullopt;
                item.model = std::nullopt;
                item.visible = true;
                item.transform = Transform(light.position, rotationFromNegativeZ(light.direction), glm::vec3(1.0f));
                item.light = LightComponent{
                    light.type,
                    light.enabled,
                    light.color,
                    light.intensity,
                    light.range,
                    light.innerConeAngle,
                    light.outerConeAngle,
                    light.castShadow,
                };
                converted.push_back(std::move(item));
            }
            for (auto& item : converted)
                description.entities.push_back(std::move(item));
            description.lighting.localLights.clear();
        }
    }  // namespace Detail
}  // namespace Incubator::Scene
