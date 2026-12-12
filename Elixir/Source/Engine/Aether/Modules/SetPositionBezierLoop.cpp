#include "epch.h"
#include "SetPositionBezierLoop.h"

#include <Engine/Aether/Core/Operations/SamplePath.h>

#include <algorithm>
#include <cmath>

namespace Elixir::Aether::Modules
{
    namespace
    {
        /**
         * @brief Evaluates a cubic segment without overflowing intermediate float products.
         * @param curve Control points of the segment.
         * @param t Parameter in the closed interval [0, 1].
         */
        glm::dvec3 Evaluate(const SBezierCurve& curve, double t)
        {
            const double u = 1.0 - t;
            return u * u * u * glm::dvec3(curve.Start) +
                3.0 * u * u * t * glm::dvec3(curve.ControlA) +
                3.0 * u * t * t * glm::dvec3(curve.ControlB) +
                t * t * t * glm::dvec3(curve.End);
        }

        /**
         * @brief Normalizes a nonzero direction without depending on its scale.
         * @param value Direction to normalize.
         * @param fallback Unit direction used when every component is zero.
         */
        glm::vec3 NormalizeDirection(const glm::vec3& value, const glm::vec3& fallback)
        {
            const auto magnitudes = glm::abs(value);
            const float scale = std::max({magnitudes.x, magnitudes.y, magnitudes.z});
            if (scale == 0)
                return fallback;
            return glm::normalize(value / scale);
        }

        /**
         * @brief Computes a unit direction with a chord fallback at stationary points.
         * @param curve Control points of the segment.
         * @param t Parameter in the closed interval [0, 1].
         */
        glm::vec3 Direction(const SBezierCurve& curve, float t)
        {
            const float u = 1.0f - t;
            const glm::vec3 derivative = 3.0f * u * u * (curve.ControlA - curve.Start) +
                6.0f * u * t * (curve.ControlB - curve.ControlA) +
                3.0f * t * t * (curve.End - curve.ControlB);
            const auto chord = NormalizeDirection(curve.End - curve.Start, {1, 0, 0});
            return NormalizeDirection(derivative, chord);
        }
    }

    SetPositionBezierLoop::SetPositionBezierLoop(
        std::vector<SBezierCurve> curves,
        float duration,
        float startOffset
    ) : m_Duration(duration),
        m_StartOffset(startOffset)
    {
        if (curves.empty() ||
            !std::isfinite(duration) ||
            duration <= 0 ||
            !std::isfinite(startOffset))
        {
            return;
        }

        std::vector<SSegment> segments;
        std::vector<double> lengths;
        double totalLength = 0;

        for (size_t index = 0; index < curves.size(); ++index)
        {
            const auto& curve = curves[index];

            for (const auto point : { curve.Start, curve.ControlA, curve.ControlB, curve.End })
            {
                for (uint32_t axis = 0; axis < 3; ++axis)
                {
                    // Keep derivative squares within the GPU float range.
                    const double limit = std::sqrt(double(std::numeric_limits<float>::max())) / 64;

                    if (!std::isfinite(point[axis]) || std::abs(double(point[axis])) > limit)
                    {
                        return;
                    }
                }
            }
            
            const auto& next = (index + 1) % curves.size();
            const auto& nextCurve = curves[next];

            if (curve.End != nextCurve.Start)
            {
                return;
            }

            SSegment segment;
            segment.Curve = curve;

            std::array<double, 32> distances{};
            glm::dvec3 previous(curve.Start);
            double length = 0;

            for (uint32_t step = 0; step < distances.size(); ++step)
            {
                const auto point = Evaluate(curve, double(step + 1) / distances.size());
                length += glm::length(point - previous);
                distances[step] = length;
                previous = point;
            }

            if (length <= 0.000001)
            {
                return;
            }

            for (size_t step = 0; step < distances.size(); ++step)
                segment.Distances[step] = float(distances[step] / length);

            segments.push_back(segment);
            lengths.push_back(length);
            totalLength += length;
        }

        double walked = 0;

        for (size_t index = 0; index < segments.size(); ++index)
        {
            auto& segment = segments[index];
            segment.Start = float(walked / totalLength);

            walked += lengths[index];

            segment.End = index + 1 == segments.size() ? 1.0f : float(walked / totalLength);

            if (segment.End <= segment.Start)
            {
                return;
            }
        }
        m_Segments = std::move(segments);
    }

    std::optional<SBezierPathSample> SetPositionBezierLoop::Sample(float timeSeconds) const
    {
        if (!IsValid() || !std::isfinite(timeSeconds))
            return std::nullopt;

        const float cycles = (timeSeconds + m_StartOffset) / m_Duration;
        if (!std::isfinite(cycles))
            return std::nullopt;

        // Subtraction can round a phase just below one up to one, which would skip the
        // final exclusive-end segment. Keep it representable by that segment instead.
        constexpr float MaxLoopPhase = 0.99999994f;

        const float phase = std::min(cycles - std::floor(cycles), MaxLoopPhase);

        for (const auto& segment : m_Segments)
        {
            if (phase < segment.Start || phase >= segment.End)
                continue;

            const float distance = (phase - segment.Start) / (segment.End - segment.Start);

            const auto found = std::lower_bound(
                segment.Distances.begin(),
                segment.Distances.end(),
                distance
            );

            const size_t index = std::min(
                size_t(found - segment.Distances.begin()),
                size_t(31)
            );

            const float lower = index == 0 ? 0 : segment.Distances[index - 1];
            const float span = segment.Distances[index] - lower;
            const float fraction = span > 0 ? (distance - lower) / span : 0;
            const float t = (float(index) + fraction) / 32.0f;

            return SBezierPathSample{
                glm::vec3(Evaluate(segment.Curve, t)),
                Direction(segment.Curve, t)
            };
        }

        return std::nullopt;
    }

    void SetPositionBezierLoop::Compile(ModuleCompileContext& context) const
    {
        if (!IsValid())
        {
            context.Fail("Invalid Bezier loop path or timing.");
            return;
        }

        const auto phase = context.Attribute(EParticleAttribute::Temp0, EOperandInput::Float);

        context.Emit(
            EOperationType::CopyFromAttribute,
            EParticleAttribute::Temp0,
            { context.Dynamic(EDynamicInput::EmissionTime) }
        );

        context.Emit(
            EOperationType::Add,
            EParticleAttribute::Temp0,
            { context.Scalar(m_StartOffset) }
        );

        context.Emit(
            EOperationType::Div,
            EParticleAttribute::Temp0,
            { context.Scalar(m_Duration) }
        );

        context.Emit(EOperationType::Frac, EParticleAttribute::Temp0, { phase });

        using SamplePath = Core::Operations::SamplePath;
        for (const auto& segment : m_Segments)
        {
            const auto& d = segment.Distances;
            for (const auto sample : {
                SamplePath::ESample::Position,
                SamplePath::ESample::UnitTangent
            })
            {
                const auto target = sample == SamplePath::ESample::Position
                    ? EParticleAttribute::Position 
                    : EParticleAttribute::Tangent;
                
                context.Emit(
                    EOperationType::SamplePath,
                    target,
                    {
                        context.Vector(segment.Curve.Start),
                        context.Vector(segment.Curve.ControlA),
                        context.Vector(segment.Curve.ControlB),
                        context.Vector(segment.Curve.End),
                        context.Value({ segment.Start, segment.End, 0, 0 }),
                        phase,
                        context.UInt(uint32_t(sample)),
                        context.Value({ d[0],  d[1],  d[2],  d[3]  }),
                        context.Value({ d[4],  d[5],  d[6],  d[7]  }),
                        context.Value({ d[8],  d[9],  d[10], d[11] }),
                        context.Value({ d[12], d[13], d[14], d[15] }),
                        context.Value({ d[16], d[17], d[18], d[19] }),
                        context.Value({ d[20], d[21], d[22], d[23] }),
                        context.Value({ d[24], d[25], d[26], d[27] }),
                        context.Value({ d[28], d[29], d[30], d[31] })
                    }
                );
            }
        }
        
        context.Emit(
            EOperationType::SetLiteral,
            EParticleAttribute::Velocity,
            { context.Vector(glm::vec3(0)) }
        );
    }

    Scope<Module> SetPositionBezierLoop::Create(
        Effect::ModuleParseContext& context,
        simdjson::ondemand::object& object
    )
    {
        const float duration = context.RequireFloat(object, "duration");
        const float offset = context.HasField(object, "startOffset")
            ? context.RequireFloat(object, "startOffset") 
            : 0;

        if (context.Failed())
            return nullptr;

        simdjson::ondemand::array array;
        if (object["curves"].get_array().get(array))
        {
            context.Fail("Bezier curves must be an array.");
            return nullptr;
        }

        std::vector<SBezierCurve> curves;
        for (auto value : array)
        {
            simdjson::ondemand::object curve;
            if (value.get_object().get(curve))
            {
                context.Fail("Each Bezier curve must be an object.");
                return nullptr;
            }

            SBezierCurve points;
            points.Start = context.RequireFloatVec<3>(curve, "start");
            points.ControlA = context.RequireFloatVec<3>(curve, "controlA");
            points.ControlB = context.RequireFloatVec<3>(curve, "controlB");
            points.End = context.RequireFloatVec<3>(curve, "end");

            if (context.Failed())
                return nullptr;

            curves.push_back(points);
        }

        auto module = CreateScope<SetPositionBezierLoop>(std::move(curves), duration, offset);
        if (!module->IsValid())
        {
            context.Fail("Invalid Bezier loop path or timing.");
            return nullptr;
        }
        
        return module;
    }
}
