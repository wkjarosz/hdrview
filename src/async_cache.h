//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#pragma once

#include <atomic>
#include <chrono>
#include <memory>
#include <smallthreadpool.h>
#include <utility>

/// A result computed on a worker thread and cached against the settings it was computed for.
/**
    The main thread requests a result with update(), which starts a computation when the cache does not match
    and none is running, and reads the result with get(). A finished computation replaces the cache; until then
    get() returns the previous result, so a reader does not wait.

    `Result` provides:
    - `Settings settings` and `bool computed`, the settings it was computed for and whether it finished;
    - `Settings::match(const Settings &)`, true when two settings describe the same result;
    - `Settings::take_content_versions(const Settings &)`, copying the other settings' versions of the
      pixels, for the streaming throttle described at update().
*/
template <typename Result>
class AsyncCache
{
public:
    using Settings = typename Result::Settings;

    AsyncCache() : m_cached(std::make_shared<Result>()), m_async(std::make_shared<Result>()) {}
    AsyncCache(const AsyncCache &)            = delete;
    AsyncCache &operator=(const AsyncCache &) = delete;
    AsyncCache(AsyncCache &&) noexcept        = default;
    AsyncCache &operator=(AsyncCache &&)      = default;
    ~AsyncCache() { cancel(); }

    /// The newest finished result, or an uncomputed one before any has finished; never null.
    Result *get()
    {
        if (m_tracker.ready() && m_async->computed)
            adopt();
        return m_cached.get();
    }

    /// Incremented each time a finished computation replaces the cache.
    int generation() const { return m_generation; }

    /// Ensure that a result for \p desired is cached or being computed.
    /**
        A running computation finishes even when the settings have changed, and then we start one for the newest
        settings. Otherwise, settings that change every frame, as while dragging a slider, would cancel each
        computation before it finished, and nothing would show until they settled. This way the cache tracks them
        as fast as results can be computed, at most one computation behind.

        Pixels streaming in from a renderer change the content version faster than a full pass can finish, so we
        start a computation for a newer version only after the cached result has been finished for a moment.

        \param compute  Called on a worker thread as `compute(Result &, const Settings &, std::atomic<bool>
                        &canceled)`; it fills in the result and sets `computed` unless canceled
    */
    template <typename Compute>
    void update(Settings desired, Compute &&compute)
    {
        if (!m_tracker.ready())
            return;
        if (m_async->computed)
            adopt();

        static constexpr auto k_min_age = std::chrono::milliseconds{200};
        if (m_cached->computed && std::chrono::steady_clock::now() - m_ready_at < k_min_age)
            desired.take_content_versions(m_cached->settings);

        if (!m_cached->computed || !m_cached->settings.match(desired))
            start(desired, std::forward<Compute>(compute));
    }

    /// Cancel any running computation and wait for it to return.
    void cancel()
    {
        if (m_canceled)
            m_canceled->store(true);
        m_tracker.wait();
    }

private:
    template <typename Compute>
    void start(const Settings &desired, Compute &&compute)
    {
        cancel();
        m_canceled = std::make_shared<std::atomic<bool>>(false);
        m_tracker  = stp::do_async(
            [result = m_async, desired, canceled = m_canceled, compute = std::forward<Compute>(compute)]() mutable
            { compute(*result, desired, *canceled); });
    }

    /// Make the finished computation the cache and allocate a fresh slot for the next one.
    void adopt()
    {
        m_cached   = std::exchange(m_async, std::make_shared<Result>());
        m_ready_at = std::chrono::steady_clock::now();
        ++m_generation;
    }

    std::shared_ptr<Result>               m_cached;
    std::shared_ptr<Result>               m_async;
    stp::ThreadPool::TaskTracker          m_tracker;
    std::shared_ptr<std::atomic<bool>>    m_canceled; ///< Shared with the task; a bare atomic cannot be moved
    std::chrono::steady_clock::time_point m_ready_at{};
    int                                   m_generation = 0;
};
