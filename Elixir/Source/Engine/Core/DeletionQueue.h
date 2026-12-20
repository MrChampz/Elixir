#pragma once

namespace Elixir
{
    struct SDeletionQueue
    {
        std::deque<std::function<void()>> Deleters;

        void Push(std::function<void()>&& fn)
        {
            Deleters.push_back(fn);
        }

        /**
         * @brief Runs the queued deleters in reverse order.
         *
         * Deleters pushed while flushing wait for the next flush.
         */
        void Flush()
        {
            // Running or destroying a deleter can release resources that push new ones.
            const auto deleters = std::exchange(Deleters, {});

            // Reverse iterate the deletion queue to execute in the correct order.
            for (auto it = deleters.rbegin(); it != deleters.rend(); ++it)
            {
                (*it)();
            }
        }
    };
}