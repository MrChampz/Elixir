#include "epch.h"
#include "Scene.h"

#include <Engine/Graphics/GraphicsContext.h>
#include <Engine/Materials/Material.h>
#include <Engine/Mesh/StaticMesh.h>

namespace Elixir::Renderer
{
    namespace
    {
        /**
         * @brief Finds the mesh-local box used to skip an object.
         * @param object Object with a mesh.
         */
        SMeshBounds FindLocalBounds(const SSceneObject& object)
        {
            if (object.LocalBounds) return *object.LocalBounds;

            for (const auto& material : object.Mesh->GetMaterials())
            {
                if (material->GetGraph().HasChannel(EMaterialChannel::WorldPositionOffset))
                {
                    constexpr auto limit = std::numeric_limits<float>::max();
                    return { glm::vec3(-limit), glm::vec3(limit) };
                }
            }

            return object.Mesh->GetLocalBounds();
        }

        /**
         * @brief Updates the world-space box of an object after it is added or moved.
         * @param data Scene contents that own the object.
         * @param index Index of the object.
         */
        void UpdateBounds(SSceneData& data, const uint32_t index)
        {
            const auto& object = data.Objects[index];
            data.Bounds[index] = TransformBounds(*object.LocalBounds, object.Transform);
        }
    }

    Scene::Scene(const GraphicsContext& context)
      : m_Data(CreateRef<SSceneData>()),
        m_Context(context) {}

    SHandle<SSceneObject> Scene::AddObject(const SSceneObject& object)
    {
        return AddObjects({ &object, 1 }).front();
    }

    std::vector<SHandle<SSceneObject>> Scene::AddObjects(
        const std::span<const SSceneObject> objects
    )
    {
        std::vector<SHandle<SSceneObject>> handles(objects.size());

        std::vector<std::pair<uint32_t, SSceneObject>> added;
        added.reserve(objects.size());

        for (size_t i = 0; i < objects.size(); ++i)
        {
            if (!objects[i].Mesh)
            {
                EE_CORE_ERROR("A scene object requires a mesh.")
                continue;
            }

            handles[i] = AcquireSlot();

            auto& object = added.emplace_back(handles[i].Index, objects[i]).second;
            object.LocalBounds = FindLocalBounds(object);
        }

        if (added.empty())
            return handles;

        m_Context.EnqueueRenderTask([data = m_Data, added = std::move(added)]
        {
            for (const auto& [index, object] : added)
            {
                if (index >= data->Objects.size())
                {
                    data->Objects.resize(index + 1);
                    data->Bounds.resize(index + 1);
                }

                data->Objects[index] = object;
                UpdateBounds(*data, index);
            }
        });

        return handles;
    }

    void Scene::SetTransform(const SHandle<SSceneObject> object, const glm::dmat4& transform)
    {
        const SSceneObjectTransform change{ object, transform };
        SetTransforms({ &change, 1 });
    }

    void Scene::SetTransforms(const std::span<const SSceneObjectTransform> transforms)
    {
        std::vector<SSceneObjectTransform> changes;
        changes.reserve(transforms.size());

        for (const auto& change : transforms)
        {
            if (!Contains(change.Object))
            {
                EE_CORE_ERROR("Cannot move an object that is not in the scene.")
                continue;
            }

            changes.push_back(change);
        }

        if (changes.empty()) return;

        m_Context.EnqueueRenderTask([data = m_Data, changes = std::move(changes)]
        {
            for (const auto& change : changes)
            {
                data->Objects[change.Object.Index].Transform = change.Transform;
                UpdateBounds(*data, change.Object.Index);
            }
        });
    }

    void Scene::RemoveObject(const SHandle<SSceneObject> object)
    {
        RemoveObjects({ &object, 1 });
    }

    void Scene::RemoveObjects(const std::span<const SHandle<SSceneObject>> objects)
    {
        std::vector<uint32_t> removed;
        removed.reserve(objects.size());

        for (const auto& object : objects)
        {
            if (!Contains(object))
            {
                EE_CORE_ERROR("Cannot remove an object that is not in the scene.")
                continue;
            }

            auto& slot = m_Slots[object.Index];
            slot.Occupied = false;
            ++slot.Generation;

            m_FreeSlots.push_back(object.Index);
            removed.push_back(object.Index);
        }

        if (removed.empty()) return;

        m_Context.EnqueueRenderTask([data = m_Data, removed = std::move(removed)]
        {
            for (const auto index : removed)
                data->Objects[index] = {};
        });
    }

    void Scene::SetEnvironment(const SSurfaceEnvironment& environment)
    {
        if (!environment.Environment || !environment.Irradiance ||
            !environment.Prefiltered || !environment.Sampler)
        {
            EE_CORE_ERROR("A scene environment requires all its textures and a sampler.")
            return;
        }

        m_Context.EnqueueRenderTask([data = m_Data, environment]
        {
            data->Lighting.Environment = environment;
        });
    }

    void Scene::SetDirectionalLight(const SDirectionalLight& light)
    {
        if (light.Direction == glm::vec3(0.0f))
        {
            EE_CORE_ERROR("A directional light requires a nonzero direction.")
            return;
        }

        m_Context.EnqueueRenderTask([data = m_Data, light]
        {
            data->Lighting.DirectionalLight = light;
        });
    }

    bool Scene::Contains(const SHandle<SSceneObject> object) const
    {
        if (object.Index >= m_Slots.size()) return false;

        const auto& slot = m_Slots[object.Index];
        return slot.Occupied && slot.Generation == object.Generation;
    }

    SHandle<SSceneObject> Scene::AcquireSlot()
    {
        auto index = static_cast<uint32_t>(m_Slots.size());

        if (m_FreeSlots.empty())
        {
            m_Slots.emplace_back();
        }
        else
        {
            index = m_FreeSlots.back();
            m_FreeSlots.pop_back();
        }

        auto& slot = m_Slots[index];
        slot.Occupied = true;

        return { index, slot.Generation };
    }
}
