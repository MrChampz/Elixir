#pragma once

namespace Elixir
{
    /** Kind of GPU queue that runs a submission. */
    enum class EQueueType : uint8_t
    {
        /** Queue that runs frames. It accepts graphics, compute, and transfer work. */
        Graphics,

        /** Queue for compute work. Backends without one use the graphics queue. */
        Compute,

        /** Queue for copies. Backends without one use the graphics queue. */
        Transfer,
    };

    /**
     * @brief Point on the timeline of a queue that marks when some GPU work completes.
     *
     * A sync point is plain data. Ask the graphics context whether it completed or wait for
     * it. Points on the same queue complete in order of their values.
     */
    struct SSyncPoint
    {
        /** Queue whose timeline holds the point. */
        EQueueType Queue = EQueueType::Graphics;

        /** Value on the timeline. Zero means that there is no work to wait for. */
        uint64_t Value = 0;

        /**
         * @brief Tell whether the point refers to submitted or published work.
         * @return False for a default point or for an upload that was rejected.
         */
        bool IsValid() const { return Value != 0; }
    };
}
