#include "epch.h"
#include "Detail/ExampleRuntime.h"

#include <bit>
#include <cmath>

namespace Elixir::Nedo
{
    namespace
    {
        /**
         * @brief Stores one float in a std140 word array without aliasing violations.
         * @param words Destination uniform words.
         * @param index Word offset in the upstream uniform layout.
         * @param value Floating-point value to encode.
         */
        void Float(std::span<uint32_t> words, size_t index, float value)
        {
            words[index] = std::bit_cast<uint32_t>(value);
        }
        /**
         * @brief Stores a vec4 in a std140 word array.
         * @param words Destination uniform words.
         * @param index First word of the vector.
         * @param value Four floating-point components.
         */
        void Vector(std::span<uint32_t> words, size_t index, const glm::vec4& value)
        {
            for (uint32_t axis = 0; axis < 4; ++axis)
                Float(words, index + axis, value[axis]);
        }
    }

    void ExampleSolver::State::Animate(float seconds)
    {
        const auto& box = Asset.m_Floats.find("box")->second;
        Frame.Seconds += seconds;
        const float time = Frame.Seconds;
        const auto previousSphere = glm::vec3(Frame.Sphere);
        const auto previousBox = glm::vec3(Frame.Box);
        float pitch = box[6], yaw = box[7], roll = box[8];
        if (Asset.HasFeature(EExampleFeature::AnimatedBox) && !ManualBox)
        {
            yaw = 0.35f + 0.45f * std::sin(time * 0.9f);
            pitch = 0.25f * std::cos(time * 0.7f);
            Frame.Box.y = 0.36f + 0.05f * std::sin(time * 1.4f);
        }
        const float cp = std::cos(pitch), sp = std::sin(pitch);
        const float cy = std::cos(yaw), sy = std::sin(yaw);
        const float cr = std::cos(roll), sr = std::sin(roll);
        Frame.BoxRotation = glm::mat3(
            glm::normalize(
                glm::vec3(cy * cr + sy * sp * sr, cp * sr, -sy * cr + cy * sp * sr)
            ),
            glm::normalize(
                glm::vec3(-cy * sr + sy * sp * cr, cp * cr, sy * sr + cy * sp * cr)
            ),
            glm::normalize(glm::vec3(sy * cp, -sp, cy * cp))
        );
        if (Asset.HasFeature(EExampleFeature::SwingingSphere) && !ManualSphere)
            Frame.Sphere.z = -0.30f + 0.52f * std::sin(time * 1.65f);
        if (Asset.HasFeature(EExampleFeature::DroppingSphere) && !ManualSphere && seconds > 0)
        {
            SphereVelocity.y -= 4.8f * seconds;
            Frame.Sphere.y += SphereVelocity.y * seconds;
            if (Frame.Sphere.y < Frame.Sphere.w)
            {
                Frame.Sphere.y = Frame.Sphere.w;
                SphereVelocity.y = -SphereVelocity.y * 0.32f;
                if (std::abs(SphereVelocity.y) < 0.08f)
                    SphereVelocity.y = 0;
            }
        }
        if (seconds > 0)
        {
            if (!ManualBox)
                BoxVelocity = (glm::vec3(Frame.Box) - previousBox) / seconds;
            if (!Asset.HasFeature(EExampleFeature::DroppingSphere) && !ManualSphere)
                SphereVelocity = (glm::vec3(Frame.Sphere) - previousSphere) / seconds;
        }
        if (Asset.HasFeature(EExampleFeature::SpinningSphere) && !ManualSphere)
            SphereVelocity = {0, 2.6f, 0};
        if (seconds > 0)
            for (uint32_t i = 0; i < 2; ++i)
            {
                const bool manual = i == 0 ? ManualSphere : ManualBox;
                const bool held = i == 0 ? HeldSphere : HeldBox;
                if (!manual || held)
                    continue;
                auto& velocity = i == 0 ? SphereVelocity : BoxVelocity;
                auto& center = i == 0 ? Frame.Sphere : Frame.Box;
                const float height = i == 0 ? Frame.Sphere.w : Frame.BoxHalf.y;
                velocity.y -= 9.81f * seconds;
                const auto next = glm::vec3(center) + velocity * seconds;
                center = glm::vec4(next, center.w);
                if (center.y < Frame.Floor + height)
                {
                    center.y = Frame.Floor + height;
                    velocity.y = std::abs(velocity.y) > .08f ? -velocity.y * .32f : 0;
                    velocity.x *= .96f;
                    velocity.z *= .96f;
                }
            }
        std::fill(PinTargets.begin(), PinTargets.end(), glm::vec4(0));
        if (Asset.HasFeature(EExampleFeature::Rods))
        {
            const auto& ids = Asset.m_Unsigned.find("hairRootIds")->second;
            const auto& roots = Asset.m_Floats.find("hairRootData")->second;
            for (size_t i = 0; i < ids.size(); ++i)
            {
                const float radius = roots[i * 3], theta = roots[i * 3 + 1];
                const float phi = roots[i * 3 + 2] + time * 0.85f;
                const glm::vec3 offset{
                    radius * std::sin(theta) * std::cos(phi),
                    radius * std::cos(theta),
                    radius * std::sin(theta) * std::sin(phi)
                };
                PinTargets[ids[i]] = glm::vec4(glm::vec3(Frame.Sphere) + offset, 1);
            }
        }
        if (Policy)
        {
            if (seconds > 0 && EpisodeStep < 96 && EpisodeStep % 2 == 0)
            {
                const float phase = float(EpisodeStep / 2) / 48;
                const glm::vec3 target0{-0.30f, 0.045f, 0.30f};
                const glm::vec3 target1{0.30f, 0.045f, 0.30f};
                const auto d0 = target0 - Frame.Grippers[0], d1 = target1 - Frame.Grippers[1];
                const auto& g0 = Frame.Grippers[0];
                const auto& g1 = Frame.Grippers[1];
                const std::array<float, 18> observation{
                    g0.x,
                    g0.y,
                    g0.z,
                    d0.x,
                    d0.y,
                    d0.z,
                    g1.x,
                    g1.y,
                    g1.z,
                    d1.x,
                    d1.y,
                    d1.z,
                    0,
                    0.03f + 0.04f * std::sin(3.14159265f * phase),
                    0,
                    0.05f,
                    phase,
                    0.5f * (glm::length(d0) + glm::length(d1))
                };
                std::array<float, 6> action{};
                if (Policy->Evaluate(observation, action))
                    for (uint32_t grip = 0; grip < 2; ++grip)
                    {
                        auto& value = Frame.Grippers[grip];
                        value.x =
                            std::clamp(value.x + action[grip * 3] * 0.72f, -0.55f, 0.55f);
                        value.y =
                            std::clamp(value.y + action[grip * 3 + 1] * 0.85f, 0.045f, 0.45f);
                        value.z =
                            std::clamp(value.z + action[grip * 3 + 2] * 0.72f, -0.55f, 0.55f);
                    }
            }
            const auto& features = Asset.m_Unsigned.find("features")->second;
            PinTargets[features[12]] = glm::vec4(Frame.Grippers[0], 1);
            PinTargets[features[13]] = glm::vec4(Frame.Grippers[1], 1);
            if (seconds > 0)
                ++EpisodeStep;
        }
    }

    void ExampleSolver::State::UniformsForStep(float seconds, bool wind, bool uploadPhysics)
    {
        const auto& counts = Asset.m_Counts;
        const auto& material = Asset.m_Floats.find("material")->second;
        const auto& capsules = Asset.m_Floats.find("capsules")->second;
        const uint32_t n = counts[0], f = counts[1], h = counts[2], e = counts[3];
        const float dt = seconds / Substeps;
        const uint32_t capsuleCount = uint32_t(capsules.size() / 12);
        std::array<uint32_t, 64> sim{};
        sim[0] = n;
        sim[1] = f;
        sim[2] = h;
        sim[3] = e;
        Float(sim, 4, dt);
        Float(sim, 5, 9.81f);
        Float(sim, 6, material[5]);
        Float(sim, 7, material[1]);
        Float(sim, 8, material[2] + material[1]);
        Float(sim, 9, ((material[2] + material[1]) * (1e-10f - 1) - material[1]) / 2e-10f);
        Float(sim, 10, material[8]);
        Float(sim, 11, material[6]);
        Float(sim, 12, material[4]);
        Float(sim, 13, 0.01f);
        Float(sim, 14, material[9]);
        Float(
            sim,
            15,
            Asset.HasFeature(EExampleFeature::SpinningSphere) && !ManualSphere ? 1.0f : 0.0f
        );
        Vector(sim, 16, glm::vec4(PullTarget, PullVertex == UINT32_MAX ? 0 : 65));
        sim[20] = PullVertex;
        sim[21] = MaxVtPairs;
        Float(sim, 22, material[0]);
        sim[23] = HashSize - 1;
        Vector(sim, 24, Frame.Sphere);
        Vector(sim, 28, glm::vec4(SphereVelocity, material[7]));
        Vector(sim, 32, Frame.Box);
        Vector(sim, 36, glm::vec4(Frame.BoxHalf, 0.12f));
        Vector(sim, 40, glm::vec4(Frame.BoxRotation[0], BoxVelocity.x));
        Vector(sim, 44, glm::vec4(Frame.BoxRotation[1], BoxVelocity.y));
        Vector(sim, 48, glm::vec4(Frame.BoxRotation[2], BoxVelocity.z));
        sim[52] = MaxEePairs;
        sim[53] = EnableEE ? 1 : 0;
        sim[54] = capsuleCount;
        sim[55] = Policy || Asset.HasFeature(EExampleFeature::Rods) ? 1 : 0;
        const glm::vec3 velocity =
            wind ? glm::vec3(material[11], material[12], material[13]) : glm::vec3(0);
        Vector(sim, 56, glm::vec4(velocity, wind ? material[14] : 0));
        Vector(sim, 60, {1, 1, wind ? 0.04f : 0, Frame.Floor});
        std::array<uint32_t, 32> dat{};
        dat[0] = n;
        dat[1] = f;
        Float(dat, 2, dt);
        Float(dat, 3, 0.85f);
        Float(dat, 4, 0.425f * material[9]);
        Float(dat, 5, Frame.Sphere.w);
        Float(dat, 6, Frame.Floor);
        dat[7] = capsuleCount;
        Vector(dat, 8, Frame.Sphere);
        Vector(dat, 12, Frame.Box);
        for (uint32_t i = 0; i < 16; ++i)
            dat[16 + i] = sim[36 + i];
        // DatParams does not use the pull radius. Reserve that word for contact clearance.
        Float(dat, 19, counts[1] > 0 ? material[8] * 0.5f : 0.0f);
        std::array<uint32_t, 388> caps{};
        caps[0] = capsuleCount;
        for (size_t i = 0; i < capsules.size(); ++i)
            Float(caps, i + 4, capsules[i]);
        std::array<uint32_t, 12> rigid{};
        rigid[0] = n;
        rigid[1] = uint32_t(Asset.m_Floats.find("rigidBodies")->second.size() / 20);
        Float(rigid, 2, dt);
        Float(rigid, 3, 9.81f);
        Float(rigid, 4, material[8]);
        Float(rigid, 5, material[7]);
        Float(rigid, 6, material[4]);
        Float(rigid, 7, Frame.Floor);
        Float(rigid, 8, 0.25f);
        Float(rigid, 9, 0.35f);
        Float(rigid, 10, 0.65f);
        Float(rigid, 11, 0.35f);
        std::array<uint32_t, 12> voxel{};
        const auto& bounds = Asset.m_Floats.find("voxelBounds")->second;
        Vector(voxel, 0, {bounds[0], bounds[1], bounds[2], counts[11] > 0 ? 1 : 0});
        Vector(
            voxel,
            4,
            {1 / std::max(bounds[3] - bounds[0], 1e-5f),
             1 / std::max(bounds[4] - bounds[1], 1e-5f),
             1 / std::max(bounds[5] - bounds[2], 1e-5f),
             dt}
        );
        Vector(voxel, 8, {material[8], material[7], material[4], float(n)});
        std::array<uint32_t, 8> tear{};
        tear[0] = f;
        tear[1] = h;
        tear[2] = Asset.HasFeature(EExampleFeature::Tearing) ? 1 : 0;
        tear[3] = Asset.HasFeature(EExampleFeature::Plasticity) ? 1 : 0;
        for (uint32_t i = 0; i < 4; ++i)
            Float(tear, i + 4, material[16 + i]);
        std::array<uint32_t, 8> rod{};
        rod[0] = uint32_t(Asset.m_Unsigned.find("rodSegs")->second.size() / 2);
        rod[1] = uint32_t(Asset.m_Unsigned.find("rodBends")->second.size() / 4);
        Vector(rod, 4, glm::vec4(velocity, wind ? material[15] : 0));
        SurfaceDat = dat;
        // Surface refinement reuses the DAT gamma word for its rigid contact clearance.
        Float(SurfaceDat, 3, RigidSurfaceRadius * .5f);
        SurfaceCaps = caps;
        if (!uploadPhysics)
            return;
        const auto slot = Context.GetFrameIndex();
        auto& uniforms = UniformSlots[slot];
        uniforms.find("sim")->second->UpdateData(sim.data(), sizeof(sim));
        uniforms.find("dat")->second->UpdateData(dat.data(), sizeof(dat));
        uniforms.find("cap_set")->second->UpdateData(caps.data(), sizeof(caps));
        uniforms.find("rp")->second->UpdateData(rigid.data(), sizeof(rigid));
        uniforms.find("vsdf")->second->UpdateData(voxel.data(), sizeof(voxel));
        uniforms.find("tearParams")->second->UpdateData(tear.data(), sizeof(tear));
        uniforms.find("rdp")->second->UpdateData(rod.data(), sizeof(rod));
        PinSlots[slot]->UpdateData(PinTargets.data(), PinTargets.size() * sizeof(glm::vec4));
        Buffers.find("PinTargetsBuf")->second = PinSlots[slot];
        for (const auto& [name, pipeline] : Stages)
        {
            const auto& shader = pipeline->GetShader();
            for (const auto& [binding, buffer] : uniforms)
                if (shader->HasBinding(binding))
                    shader->BindConstantBuffer(binding, buffer);
            if (shader->HasBinding("PinTargetsBuf"))
                shader->BindStorageBuffer("PinTargetsBuf", PinSlots[slot]);
        }
    }
}
