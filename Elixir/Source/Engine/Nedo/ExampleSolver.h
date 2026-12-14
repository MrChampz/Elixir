#pragma once

#include <Engine/Nedo/ExampleAsset.h>
#include <array>
#include <Engine/Graphics/Buffer.h>
#include <Engine/Graphics/GraphicsContext.h>
#include <Engine/Graphics/Shader/ShaderLoader.h>

namespace Elixir::Nedo
{
    /** GPU streams produced for rendering a preset without CPU position copies. */
    struct SExampleSurface
    {
        /** One xyz position in each float4. */
        Ref<Buffer> Positions;
        /** One unit xyz normal in each float4. */
        Ref<Buffer> Normals;
        /** RGB color and material identifier per vertex. */
        Ref<Buffer> Colors;
        /** Current coarse face areas; zero means a torn face when Tearing is enabled. */
        Ref<Buffer> FaceAreas;
        Ref<IndexBuffer> Indices;
        /** Triangle vertex IDs for portable vertex pulling and per-face tear visibility. */
        Ref<Buffer> TriangleVertices;
        uint32_t VertexCount = 0, IndexCount = 0;
        bool Tearing = false;
        /** Five float4 records per coupled rigid body, matching rigid_couple.cs.glsl. */
        Ref<Buffer> RigidBodies;
        uint32_t RigidBodyCount = 0;
        /** Interleaved position and normal float4 pairs for the static torus obstacle. */
        Ref<Buffer> ObstacleVertices;
        uint32_t ObstacleVertexCount = 0;
    };

    /** Describes the visible analytic colliders at the current simulation time. */
    struct SExampleFrame
    {
        /** Sphere center and radius, in meters. */
        glm::vec4 Sphere{};
        /** Box center in xyz; w enables the collider. */
        glm::vec4 Box{};
        /** Box half extents, in meters. */
        glm::vec3 BoxHalf{};
        glm::mat3 BoxRotation{1};
        /** Consecutive start/end xyz and radius records for each capsule. */
        std::vector<glm::vec4> CapsuleEndpoints;
        /** The folding actor's two gripper positions, in meters. */
        std::array<glm::vec3, 2> Grippers{};
        float Floor = 0, Seconds = 0;
    };

    /** Reports a free simulation vertex selected by a world-space ray. */
    struct SExamplePick
    {
        uint32_t Vertex = UINT32_MAX;
        glm::vec3 Position{};
        /** Positive distance along the normalized ray, in meters. */
        float Distance = 0;
    };

    /** Identifies an analytic collider that can be dragged and thrown. */
    enum class EExampleCollider
    {
        Sphere,
        Box
    };

    /** Runs the complete tinyNeDO preset physics on the engine graphics queue. */
    class ELIXIR_API ExampleSolver final
    {
      public:
        /**
         * @brief Creates the physics and rendering resources for one exported preset.
         * @param context Initialized graphics context that outlives the solver.
         * @param loader Shader loader belonging to the context.
         * @param scene Path to a validated .nedoscene asset.
         * @param weights Path to the existing v3 width-32 FP32 checkpoint.
         * @param shaders Directory containing the neural and Examples shader subdirectory.
         * @pre Call on the rendering thread.
         * @return A solver, or null after logging a resource or input failure.
         */
        static Scope<ExampleSolver> Create(
            const GraphicsContext& context,
            const ShaderLoader& loader,
            const std::filesystem::path& scene,
            const std::filesystem::path& weights,
            const std::filesystem::path& shaders = "./Shaders/Nedo"
        );
        /** @brief Releases resources after submitted device work completes. */
        ~ExampleSolver();
        /**
         * @brief Records a complete preset step without submitting or waiting.
         * @param command Recording command buffer on the graphics queue.
         * @param seconds Frame duration between 0.00001 and 0.1 seconds.
         * @param wind Enables the preset's configured aerodynamic forces.
         * @pre Record at most one step per frame slot before drawing its surface.
         * @return True when inputs and resource state are valid.
         */
        bool RecordStep(const Ref<CommandBuffer>& command, float seconds, bool wind = true);
        /**
         * @brief Records a full reset of geometry, history, tearing, and rigid state.
         * @param command Recording command buffer that precedes the next step or draw.
         */
        void RecordReset(const Ref<CommandBuffer>& command);
        /**
         * @brief Advances the same preset synchronously for tests and offline use.
         * @param seconds Frame duration in seconds.
         * @param wind Enables the preset's configured aerodynamic forces.
         */
        bool Step(float seconds, bool wind = true);
        /**
         * @brief Records surface subdivision, smooth normals, or camera-facing hair ribbons.
         * @param command Recording command buffer receiving the surface commands.
         * @param camera World-space camera position for ribbon facing.
         */
        void RecordSurface(const Ref<CommandBuffer>& command, const glm::vec3& camera);
        /**
         * @brief Records surface geometry with full or interpolated smooth normals.
         * @param command Recording command buffer receiving the surface commands.
         * @param camera World-space camera position for ribbon facing.
         * @param fullResolutionNormals Gathers final-mesh normals when true. When false,
         * collision-refined surfaces interpolate normals from their base mesh. Other surfaces
         * still gather final-mesh normals.
         */
        void RecordSurface(
            const Ref<CommandBuffer>& command,
            const glm::vec3& camera,
            bool fullResolutionNormals
        );
        /**
         * @brief Reads current simulation positions and masses for diagnostics or picking.
         * @param positions Destination with one float4 per simulation vertex.
         */
        bool ReadPositions(std::span<glm::vec4> positions) const;
        /**
         * @brief Picks a free simulation vertex near a normalized world-space ray.
         * @param origin World-space ray origin.
         * @param direction Normalized ray direction.
         * @param radius Maximum perpendicular distance to the ray, in meters.
         * @return The nearest selected vertex, or no result.
         */
        std::optional<SExamplePick> Pick(
            const glm::vec3& origin,
            const glm::vec3& direction,
            float radius = 0.06f
        ) const;
        /**
         * @brief Enables or releases the upstream Gaussian pinch-pull force.
         * @param vertex Free vertex to pull, or UINT32_MAX to release.
         * @param target World-space pull target in meters.
         */
        void SetPull(uint32_t vertex, const glm::vec3& target);
        /**
         * @brief Drags or throws an analytic collider and disables its scripted motion.
         * @param collider Sphere or box to manipulate.
         * @param position World-space collider center in meters.
         * @param velocity Release or dragging velocity in meters per second.
         * @param held Whether the pointer still holds the collider.
         */
        void SetCollider(
            EExampleCollider collider,
            const glm::vec3& position,
            const glm::vec3& velocity,
            bool held
        );
        /** @brief Returns the validated immutable preset data. */
        const ExampleAsset& GetAsset() const;
        /** @brief Returns the streams used by the examples renderer. */
        const SExampleSurface& GetSurface() const;
        /** @brief Returns the current analytic collider and actor transforms. */
        const SExampleFrame& GetFrame() const;

      private:
        struct State;
        /**
         * @brief Takes ownership of initialized preset state.
         * @param state Prepared CPU and GPU resources.
         */
        explicit ExampleSolver(Scope<State> state);
        Scope<State> m_State;
    };
}
